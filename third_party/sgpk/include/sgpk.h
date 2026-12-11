/* SGPK 投影存档格式：稳定的 C ABI（静态库 libsgpk / sgpk.lib）。
 *
 * 目的：让 C/C++、Python(ctypes)、JS(FFI/WASM)、Rust(bindgen/FFI)、Go(cgo) 等
 * 用同一套 ABI 解析 .sgpk，不需要各自复刻格式细节。
 *
 * 约定：
 *   - 所有返回的 const char* / 数组指针归 reader 所有，reader 关闭后失效。
 *   - 所有函数返回 0 表示成功，非 0 表示失败；失败原因用 sgpk_last_error 取。
 *   - 线程安全：一个 reader 不要跨线程并发调用；不同 reader 互不影响。
 */
#ifndef SGPK_H
#define SGPK_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct sgpk_reader sgpk_reader;

typedef struct sgpk_structure_info {
    const char* name;    /* UTF-8，归 reader 所有 */
    int32_t     min[3];  /* 结构最小角（世界坐标） */
    int32_t     size[3]; /* 结构尺寸 */
    uint64_t    cells;   /* 非默认格数 */
    uint32_t    chunks;  /* 16³ 区块数 */
} sgpk_structure_info;

typedef struct sgpk_state {
    const char* key;   /* UTF-8 */
    const char* value; /* UTF-8 */
    uint8_t     type;  /* 1=Byte, 3=Int, 8=String（沿用 NBT 类型号） */
} sgpk_state;

typedef struct sgpk_palette_item {
    const char*       name;        /* UTF-8 */
    uint32_t          state_count; /* states 数组长度 */
    const sgpk_state* states;      /* 归 reader 所有 */
} sgpk_palette_item;

/* 打开文件。成功返回句柄；失败返回 NULL，并把错误写入 *out_error（可为 NULL）。 */
sgpk_reader* sgpk_open(const char* path, const char** out_error);
void         sgpk_close(sgpk_reader* reader);

/* 最近一次失败原因；reader 为 NULL 时返回全局最近错误。 */
const char* sgpk_last_error(const sgpk_reader* reader);

size_t sgpk_structure_count(const sgpk_reader* reader);
int    sgpk_structure_at(const sgpk_reader* reader, size_t index, sgpk_structure_info* out);

size_t sgpk_palette_count(const sgpk_reader* reader, size_t structure_index);
int    sgpk_palette_at(const sgpk_reader* reader, size_t structure_index, size_t palette_index,
                       sgpk_palette_item* out);

/* 解码一个结构的满网格（x·sizeY·sizeZ + y·sizeZ + z），-1 表示默认。
 * out_grid 必须有 size[0]*size[1]*size[2] 个 int32。 */
int sgpk_decode_grid(const sgpk_reader* reader, size_t structure_index, int32_t* out_grid);


/* ───────────────────────── 附加层 / 方块实体（读取） ───────────────────────── */

typedef struct sgpk_liquid {
    uint32_t cell;       /* 结构线性下标 */
    uint32_t palette_id; /* 指向该结构调色板 */
} sgpk_liquid;

typedef struct sgpk_block_entity {
    uint64_t       cell;     /* 结构线性下标 */
    const uint8_t* nbt;      /* 原始 NBT 字节，归 reader 所有 */
    uint32_t       nbt_size;
} sgpk_block_entity;

size_t sgpk_liquid_count(const sgpk_reader* reader, size_t structure_index);
int    sgpk_liquid_at(const sgpk_reader* reader, size_t structure_index, size_t index, sgpk_liquid* out);

size_t sgpk_block_entity_count(const sgpk_reader* reader, size_t structure_index);
int    sgpk_block_entity_at(const sgpk_reader* reader, size_t structure_index, size_t index,
                            sgpk_block_entity* out);

/* ───────────────────────── 一次取用整个结构（直接使用） ───────────────────────── */

/* 由 sgpk_load 分配、sgpk_free_structure 释放（包括内部所有字符串/数组）。 */
typedef struct sgpk_structure_data {
    sgpk_structure_info  info;
    uint32_t             palette_count;
    sgpk_palette_item*   palette;   /* 每项 states 归本结构所有 */
    int32_t*             grid;      /* info.size 体积，-1 = 默认 */
    uint32_t             liquid_count;
    sgpk_liquid*         liquids;
    uint32_t             block_entity_count;
    sgpk_block_entity*   block_entities;
    void*                internal;  /* 不要访问 */
} sgpk_structure_data;

/* 打开文件并一次性解码指定结构；成功返回 0，*out 由调用方 free。 */
int  sgpk_load(const char* path, size_t structure_index, sgpk_structure_data* out,
               const char** out_error);
void sgpk_free_structure(sgpk_structure_data* data);

/* ───────────────────────── 直接创建 SGPK（写入） ───────────────────────── */

typedef struct sgpk_writer sgpk_writer;

/* 写入一个结构需要的数据；指针内容在 add 时复制，调用返回后即可释放。 */
typedef struct sgpk_structure_input {
    const char*       name;          /* UTF-8，可为 NULL */
    int32_t           min[3];
    int32_t           size[3];
    uint32_t          palette_count;
    const sgpk_palette_item* palette; /* 0 号应为默认方块（空气） */
    const int32_t*    grid;           /* size 体积；NULL 视为全默认 */
    uint32_t          liquid_count;
    const sgpk_liquid* liquids;
    uint32_t          block_entity_count;
    const sgpk_block_entity* block_entities; /* nbt 字节会被复制 */
} sgpk_structure_input;

/* 创建写入器；finish 时写文件。成功返回句柄，失败返回 NULL。 */
sgpk_writer* sgpk_writer_create(const char* path, const char** out_error);
int          sgpk_writer_add(sgpk_writer* writer, const sgpk_structure_input* structure,
                             const char** out_error);
int          sgpk_writer_finish(sgpk_writer* writer, const char** out_error);
void         sgpk_writer_destroy(sgpk_writer* writer);
const char*  sgpk_writer_last_error(const sgpk_writer* writer);
uint64_t     sgpk_writer_bytes(const sgpk_writer* writer);

/* 版本信息（便于 FFI 绑定自检）。 */
uint32_t sgpk_format_major(void);
uint32_t sgpk_format_minor(void);
const char* sgpk_version_string(void);

#ifdef __cplusplus
} /* extern "C" */
#endif

#endif /* SGPK_H */
