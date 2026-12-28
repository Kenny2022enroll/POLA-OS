// 存储优化: libstdc++ 异常支撑桩。
// 注意: 本文件曾桩化 MDNSResponder 以省 26KB, 但 tools/ota.py 通过
// pola-os.local (mDNS) 发现设备, 属文档化功能, 故保留真实 mDNS。
// ---- std 异常桩 ----
// 本固件以 -fno-exceptions 编译, 任何 throw 都是不可达路径（等价
// terminate/abort）。STL 容器(如 NimBLE 内部 vector)的越界/OOM 分支
// 会引用 __throw_* 符号, 桩化后整条 functexcept -> eh_* 链 (~6KB)
// 不再进入链接。
extern "C" void abort(void);
#define STUB_THROW(mangled, params) extern "C" void mangled params { abort(); }
// functexcept.o 的全部符号（逐一对齐, 缺一个都会把整个 .o 拉回链接）
STUB_THROW(_ZSt16__throw_bad_castv, ())
STUB_THROW(_ZSt17__throw_bad_allocv, ())
STUB_THROW(_ZSt18__throw_bad_typeidv, ())
STUB_THROW(_ZSt19__throw_logic_errorPKc, (const char*))
STUB_THROW(_ZSt19__throw_range_errorPKc, (const char*))
STUB_THROW(_ZSt20__throw_domain_errorPKc, (const char*))
STUB_THROW(_ZSt20__throw_length_errorPKc, (const char*))
STUB_THROW(_ZSt20__throw_out_of_rangePKc, (const char*))
STUB_THROW(_ZSt21__throw_bad_exceptionv, ())
STUB_THROW(_ZSt21__throw_runtime_errorPKc, (const char*))
STUB_THROW(_ZSt22__throw_overflow_errorPKc, (const char*))
STUB_THROW(_ZSt23__throw_underflow_errorPKc, (const char*))
STUB_THROW(_ZSt24__throw_invalid_argumentPKc, (const char*))
STUB_THROW(_ZSt24__throw_out_of_range_fmtPKcz, (const char*, ...))
// 其他零散 throw（ArduinoOTA std::function 等）
STUB_THROW(_ZSt25__throw_bad_function_callv, ())
STUB_THROW(_ZSt28__throw_bad_array_new_lengthv, ())
STUB_THROW(_ZSt19__throw_range_subscript_errorPKc, (const char*))

// ---- operator new/delete 自定义版 ----
// 标准 operator new 的 OOM 路径内联 throw(bad_alloc), 会把整套
// __cxa_* 异常运行时 (~2.5KB) 拉进镜像。本固件 -fno-exceptions,
// OOM 时 abort() 语义等价（new 返回失败本就无法恢复）。
#include <stddef.h>
extern "C" void* malloc(size_t);
extern "C" void free(void*);
void* operator new(size_t sz) {
    void* p = malloc(sz ? sz : 1);
    if (!p) abort();
    return p;
}
void* operator new[](size_t sz) {
    void* p = malloc(sz ? sz : 1);
    if (!p) abort();
    return p;
}
void operator delete(void* p) noexcept { free(p); }
void operator delete[](void* p) noexcept { free(p); }
void* operator new(size_t sz, const void*) noexcept { return sz ? malloc(sz) : nullptr; }
// nothrow 版: 预编译 vfs/FS 库的 make_shared 引用; 标准实现的失败路径
// 引用 std::terminate/__cxa_begin_catch 链, 这里直接返回 null(语义一致)
#include <new>
void* operator new(size_t sz, const std::nothrow_t&) noexcept {
    return sz ? malloc(sz) : nullptr;
}
void* operator new[](size_t sz, const std::nothrow_t&) noexcept {
    return sz ? malloc(sz) : nullptr;
}

// ---- personality 桩 ----
// 预编译 IDF blob(nvs/WiFi) 的 .eh_frame 引用 unwind personality;
// 全固件无 throw 点, personality 永不执行。
extern "C" int __gxx_personality_v0(int, int, unsigned, void*, void*) { return 0; }
extern "C" void __cxa_pure_virtual(void) { abort(); }
// eh_personality.o 的另一符号, 防止整个成员被拉回
extern "C" void __cxa_call_unexpected(void*) { abort(); }
