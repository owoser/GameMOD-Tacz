#pragma once

/// TaCZ-Bedrock 公开 C++ API 的导出/导入宏（基岩版特有，Java 无对应）。
/// - 构建 tacz.dll 时定义 `TACZ_EXPORT` → `__declspec(dllexport)`
/// - 构建静态库 / 单元测试程序时定义 `TACZ_STATIC` → 空
/// - 依赖方模组（硬依赖，或通过 `/DELAYLOAD` 软依赖）→ `__declspec(dllimport)`
/// 预先定义了 `TACZ_API` 时不会覆盖。
#ifndef TACZ_API
#if defined(TACZ_STATIC)
#define TACZ_API
#elif defined(TACZ_EXPORT)
#define TACZ_API __declspec(dllexport)
#else
#define TACZ_API __declspec(dllimport)
#endif
#endif

/// `[[nodiscard]] TACZ_API`：用于返回值不应被忽略的导出函数。
#ifndef TACZ_NDAPI
#define TACZ_NDAPI [[nodiscard]] TACZ_API
#endif
