// 存储优化: 迷你格式化引擎（实现见 MiniFmt.cpp）。
// 通过在链接时以同名强符号覆盖 newlib 的 printf 家族, 使
// vfprintf/svfprintf/vfiprintf/svfiprintf/svfscanf 等 ~50KB 归档成员
// 不再进入固件。用法: 无 —— 链接器自动选择本实现。
// 若任何代码使用了本引擎不支持的格式规范, 需先在 MiniFmt.cpp 补齐。
#pragma once
