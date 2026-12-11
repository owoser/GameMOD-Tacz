# StructGenPack（SGPK）

SGPK 是一种面向 **Minecraft 投影与结构** 的单文件存档格式：多包封存、可随机访问、
单结构不受 800 万格限制；同时提供一个不依赖 Minecraft 服务端的 C++ 静态库与稳定 C ABI，
让 C / C++ / Python / JavaScript / Rust / Go 都能读写同一种 `.sgpk` 文件。

本项目是 **独立库**：不依赖 LitematicaBE、StructGen 或任何 Minecraft 服务端组件，
采用 **MIT License**，格式规范与实现都是本项目自己的。

## 示例

写入一个 `.sgpk`（C ABI，完整示例见 [C ABI 参考](docs/api-c.md)）：

```c
sgpk_structure_input input = {0};
input.name = "demo";
input.size[0] = 2; input.size[1] = 1; input.size[2] = 2;
input.palette_count = 2;
input.palette = palette;   /* palette[0] 必须是默认方块（空气） */
input.grid = grid;         /* x·sizeY·sizeZ + y·sizeZ + z，-1 = 默认 */

const char* error = NULL;
sgpk_writer* writer = sgpk_writer_create("demo.sgpk", &error);
sgpk_writer_add(writer, &input, &error);
sgpk_writer_finish(writer, &error);
sgpk_writer_destroy(writer);
```

读取（一次拿整个结构；也可以分步随机访问）：

```c
sgpk_structure_data data;
if (sgpk_load("demo.sgpk", 0, &data, &error) == 0) {
    /* data.info / data.palette / data.grid / data.liquids / data.block_entities */
    sgpk_free_structure(&data);
}
```

## 组成

| 部分 | 内容 |
|---|---|
| 格式规范 | [docs/format.md](docs/format.md)：文件布局、manifest、调色板、区块记录、包与段 |
| C++ 库 | `include/sgpk/` + `src/`（C++20，仅依赖标准库与 miniz） |
| C ABI | `include/sgpk.h`：读取、写入、一次性读取、附加层/方块实体 |
| 多语言 | `reference/`：Python / JavaScript / Rust / Go 的参考读写实现 |
| 预编译库 | `prebuilt/windows-x64/`：自包含 `sgpk.lib` + 头文件 + 校验和 |

## 从这里开始

- [构建与预编译库](docs/build.md)：xmake 构建、CMake/MSVC 链接、预编译包用法
- [格式规范](docs/format.md)：想自己实现解析器或检查文件时读这个
- [C ABI 参考](docs/api-c.md)：所有函数、所有权规则与错误处理
- [C++ API](docs/api-cpp.md)：`writeSgpk` / `Reader` / 数据结构
- [多语言绑定](docs/bindings.md)：Python / JS / Rust / Go 的读写示例

## 本站内容

- **指南**：[构建](docs/build.md) · [多语言绑定](docs/bindings.md)
- **参考**：[格式规范](docs/format.md) · [C ABI](docs/api-c.md) · [C++ API](docs/api-cpp.md)
- **示例**：[examples/sample.sgpk](examples/sample.sgpk)（两个结构，含偏移结构）
- **文档索引**：[docs/README.md](docs/README.md)

## 设计要点

- **单文件多包**：写入端按未压缩字节数自动切包（默认 1 MiB），每包独立 CRC；读取端按 manifest 定位到包与偏移，可只解码需要的区块。
- **分块 + 结构级兜底**：默认 16³ 区块记录（带裁剪尺寸 `dx,dy,dz`，支持均匀 / 位打包 / RLE / 列式 RLE / 稀疏 / 全局调色板等模式）；结构较小时也会比较「整条位打包」，按压缩后大小取小。
- **规模**：单结构格数只受 64 位计数限制，不再有 800 万格上限。
- **压缩率是数据相关的**：重复 / 稀疏 / 薄片数据通常优于 `.litematic`，高熵数据最多持平；库不对此作绝对承诺。
- **跨语言一致性**：格式细节只写在规范里；`reference/` 下各语言实现与 C++ 写入端可互相读写，示例文件见 `examples/`。

## 许可

MIT License，见 [LICENSE](LICENSE)。内置的 miniz（raw deflate / inflate / CRC32）为 public domain / Unlicense，
见 [prebuilt/windows-x64/THIRD_PARTY_NOTICES.md](prebuilt/windows-x64/THIRD_PARTY_NOTICES.md)。

本项目不包含、也不链接 StructGen（LGPL-3.0）或 LitematicaBE（AGPL-3.0）的代码。
