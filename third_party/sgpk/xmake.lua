--[[
    StructGenPack（SGPK）：投影/结构存档格式的静态库。
    独立项目，纯 MIT；不依赖 LitematicaBE 或 StructGen 的代码与构建。

    产物：
      sgpk   静态库（C++ 编解码 + 稳定 C ABI）

    用法：
      XMAKE_STATS=false xmake -y
      # 产物：build/windows/x64/release/sgpk.lib

    预编译库见 prebuilt/windows-x64/，使用方式见 docs/build.md。
]]

add_rules("mode.release")
add_requires("miniz")

target("sgpk")
    set_kind("static")
    set_languages("c++20")
    add_cxflags("/utf-8")
    add_packages("miniz")
    add_includedirs("include")
    add_files("src/*.cpp")
